// In-game Purah Pad map collectible hints & interactive overlay (map_hints.h).
//
// Reads build-cache/map-hints.txt next to totk.exe (written by installer/companion/api_map.py write_game_hints from
// the player's own RomFS). No game data lives in the repository.
//
// Whether the map is open and what it shows: runtime/map_view.c. One more field of its screen:
//   +0xBF0 (1.4.3: +0xC80) u64  the points of Hero's Path: memory it has from its opening to the end of its closing, else
//   0. The code that draws the line reads it, and a log of the open screen on 1.2.1 agreed. (+0x308 is no such sign: it
//   says what is under the cursor, 0 for nothing, 1 for Link and 12 for a stamp.)
//
// GameData completion checks (1.2.1 and 1.4.3, same as runtime/map_chests.c and runtime/armor_sets.c):
//   - rule 'G': 64-bit actor hash in GameDataMgr's sorted key table (+0xC58 count, +0xC60 ptr, +12 used byte)
//   - rule 'B': 32-bit hash of a bool flag
//   - rule 'C': 32-bit hash of an enum flag that is CLEAR (1654019904)
//   - rule 'O': 32-bit hash of an enum flag that is OPEN (404286466)
//
// The sensor's Koroks and shrines (sensor_targets.c) come from the same list: map_hints_nearest.
#include "map_hints.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "layout.h"
#include "map_view.h"
#include "mirror_world.h"
#include "platform/platform.h"
#include "sensor_targets.h"

#define GMD_KEYS_COUNT 0xC58
#define GMD_KEYS 0xC60
#define KEY_USED 12
#define GMD_BOOLS 0x10      // see flag_table; the last step of the game's bool and enum getters
#define BOOL_STRIDE 0x18
#define BOOL_VALUE 0x16
#define GMD_ENUMS 0x250
#define ENUM_STRIDE 0x38
#define ENUM_VALUE 0x1C

#define ENUM_CLEAR 1654019904u
#define ENUM_OPEN 404286466u
#define ENUM_ENTER 2121473774u   // a shrine the player has been in

#define MAX_HINTS 16384
#define MAX_REGIONS 24

typedef struct {
    uint64_t hash;
    float x, y, z;
    uint8_t kind;     // MH_KIND_*
    uint8_t layer;    // 0 Sky, 1 Surface, 2 Depths
    uint8_t region;   // 0..MAX_REGIONS-1
    char rule;        // 'G', 'B', 'C', 'O'
    char label[48];
} HintItem;

typedef struct {
    float x, z;
    uint32_t tower_hash;
    uint8_t unlocked;
    char name[64];
} HintRegion;

static const struct Game {
    uint64_t gmd_slot;
    uint32_t path_points;   // in the map's screen
} g121 = {0x462E3D8, 0xBF0}, g143 = {0x395DFF0, 0xC80};

static const struct Game *game(void) {
    return rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : NULL;
}

static PlatMutex lock = PLAT_MUTEX_INIT;
static HintItem *items;
static uint8_t *done_flags;
static int nitems;
static HintRegion regions[MAX_REGIONS];
static int nregions;
static int64_t loaded_time = -1;        // when the list read last was written, -1 none read yet, 0 there was none
static int unmarked = 1;           // the list is new: what the save has found is not in done_flags yet
static volatile uint64_t map_screen;
static volatile int32_t blocked;   // a list or window of the map has the D-pad
static volatile int32_t held;      // D-pad Down is held long enough to ask for the hints
static float fade_alpha;
static uint64_t last_fade_ms;

void map_hints_fuzzy_offset(uint64_t hash, float radius_world, float *dx, float *dz) {
    // SplitMix64 hash -> deterministic angle and radial fraction in [0.15, 0.65] so the real spot stays inside the circle.
    uint64_t h = hash + 0x9E3779B97F4A7C15ull;
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    h = h ^ (h >> 31);
    float angle = (float)(h & 0xFFFFu) * (6.2831853f / 65536.0f);
    float frac = 0.15f + 0.50f * ((float)((h >> 16) & 0xFFFFu) / 65535.0f);
    *dx = cosf(angle) * radius_world * frac;
    *dz = sinf(angle) * radius_world * frac;
}

static int parse_mode(void) {
    const char *v = cfg_value("TOTK_MAP_HINTS");
    if (!v || !*v || !strcmp(v, "off") || !strcmp(v, "0")) return MH_MODE_OFF;
    if (!strcmp(v, "fuzzy")) return MH_MODE_FUZZY;
    if (!strcmp(v, "exact")) return MH_MODE_EXACT;
    return MH_MODE_OFF;
}

static int hints_path(char *out, size_t n) {
    if (!plat_exe_path(out, n)) return 0;
    char *cut = strrchr(out, '/'), *back = strrchr(out, '\\');
    if (back > cut) cut = back;
    if (!cut) return 0;
    return snprintf(cut + 1, n - (size_t)(cut + 1 - out), "build-cache/map-hints.txt") < (int)(n - (size_t)(cut + 1 - out));
}

static int kind_from_char(char c) {
    switch (c) {
    case 'K': return MH_KIND_KOROK;
    case 'S': return MH_KIND_SHRINE;
    case 'C': return MH_KIND_CAVE;
    case 'B': return MH_KIND_BOSS;
    case 'T': return MH_KIND_CHEST;
    default: return -1;
    }
}

// Reads the list again when the companion has written it since.
static void load_catalog(void) {
    char path[2100];
    uint64_t size = 0;
    int64_t written = 0;
    int have = hints_path(path, sizeof path) && plat_fs_mtime(path, &written);
    plat_mutex_lock(&lock);
    int same = have ? written == loaded_time : loaded_time == 0;
    plat_mutex_unlock(&lock);
    if (same) return;
    uint8_t *text = have ? plat_file_read(path, &size) : NULL;
    int text_read = text != NULL;   // else it is tried again next time
    HintItem *list = NULL;
    HintRegion regs[MAX_REGIONS];
    memset(regs, 0, sizeof regs);
    int n = 0, nr = 0;
    if (text) {
        list = malloc(sizeof *list * MAX_HINTS);
        char *line = (char *)text, *end = (char *)text + size;
        while (list && line < end) {
            char *next = memchr(line, '\n', (size_t)(end - line));
            if (!next) next = end;
            char buf[256];
            size_t len = (size_t)(next - line) < sizeof buf - 1 ? (size_t)(next - line) : sizeof buf - 1;
            memcpy(buf, line, len);
            buf[len] = 0;
            if (len && buf[len - 1] == '\r') buf[len - 1] = 0;

            if (!strncmp(buf, "# REGION ", 9)) {
                int rid = -1, off = 0;
                float tx = 0, tz = 0;
                unsigned long long th = 0;
                if (sscanf(buf + 9, "%d %f %f %llu %n", &rid, &tx, &tz, &th, &off) >= 4 &&
                    rid >= 0 && rid < MAX_REGIONS && isfinite(tx) && isfinite(tz)) {
                    regs[rid].x = tx;
                    regs[rid].z = tz;
                    regs[rid].tower_hash = (uint32_t)th;
                    regs[rid].unlocked = 0;
                    snprintf(regs[rid].name, sizeof regs[rid].name, "%s", off > 0 ? buf + 9 + off : "");
                    if (rid + 1 > nr) nr = rid + 1;
                }
            } else if (buf[0] != '#' && buf[0] != '\0' && n < MAX_HINTS) {
                char kc = 0, lc = 0, rc = 0;
                int rid = 0, off = 0;
                float x = 0, y = 0, z = 0;
                unsigned long long h = 0;
                if (sscanf(buf, "%c %c %d %f %f %f %c %llu %n", &kc, &lc, &rid, &x, &y, &z, &rc, &h, &off) >= 8) {
                    int k = kind_from_char(kc);
                    if (k >= 0 && (lc == 'S' || lc == 'G' || lc == 'U') && rid >= 0 && rid < MAX_REGIONS &&
                        isfinite(x) && isfinite(y) && isfinite(z) && (rc == 'G' || rc == 'B' || rc == 'C' || rc == 'O')) {
                        HintItem it = {0};
                        it.hash = (uint64_t)h;
                        it.x = x;
                        it.y = y;
                        it.z = z;
                        it.kind = (uint8_t)k;
                        it.layer = (uint8_t)(lc == 'S' ? 0 : lc == 'G' ? 1 : 2);
                        it.region = (uint8_t)rid;
                        it.rule = rc;
                        snprintf(it.label, sizeof it.label, "%s", off > 0 ? buf + off : "");
                        list[n++] = it;
                    }
                }
            }
            line = next + 1;
        }
        free(text);
    }
    uint8_t *flags = n ? calloc((size_t)n, 1) : NULL;
    plat_mutex_lock(&lock);
    free(items);
    free(done_flags);
    items = list;
    done_flags = flags;
    nitems = flags ? n : 0;
    memcpy(regions, regs, sizeof regions);
    nregions = nr;
    loaded_time = text_read ? written : 0;
    unmarked = 1;
    plat_mutex_unlock(&lock);
    static int logged = -1;
    if (n != logged) rt_log("map hints: %d places in %d regions%s", n, nr, n == MAX_HINTS ? " (the list is longer)" : ""), logged = n;
}

static uint64_t get_gmd_mgr(const struct Game *g) {
    uint64_t s = 0, mgr = 0;
    if (!g || !mem_guest_readable(MOD_MAIN_BASE + g->gmd_slot, 8)) return 0;
    memcpy(&s, (const void *)(uintptr_t)(MOD_MAIN_BASE + g->gmd_slot), 8);
    if (!s || (s & 7) || !mem_guest_readable(s, 8)) return 0;
    memcpy(&mgr, (const void *)(uintptr_t)s, 8);
    if (!mgr || (mgr & 7) || !mem_guest_readable(mgr + GMD_KEYS_COUNT, 16)) return 0;
    return mgr;
}

static uint64_t key_table(uint64_t mgr, uint64_t *count) {
    uint64_t n = 0, t = 0;
    memcpy(&n, (const void *)(uintptr_t)(mgr + GMD_KEYS_COUNT), 8);
    memcpy(&t, (const void *)(uintptr_t)(mgr + GMD_KEYS), 8);
    if (!n || n > (1u << 22) || !t || (t & 7) || !mem_guest_readable(t, n * 16)) return 0;
    *count = n;
    return t;
}

static int key_used(uint64_t table, uint64_t count, uint64_t key) {
    uint64_t lo = 0, hi = count;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2, k = 0;
        memcpy(&k, (const void *)(uintptr_t)(table + mid * 16), 8);
        if (k == key) return ((const volatile uint8_t *)(uintptr_t)table)[mid * 16 + KEY_USED] != 0;
        if (k < key) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

// One of the manager's own tables: a count and a list of values, and an open-addressed table of (flag hash, index)
// pairs that starts at hash % capacity and ends at an empty key. The game's getters take a flag inside a struct; a
// flag of its own is found here directly, as their last step does.
typedef struct {
    uint64_t values, keys;
    uint32_t count, capacity, stride, at;
} FlagTable;

static FlagTable flag_table(uint64_t mgr, uint32_t base, uint32_t stride, uint32_t at) {
    FlagTable t = {.stride = stride, .at = at};
    if (!mem_guest_readable(mgr + base, 0x20)) return t;
    memcpy(&t.count, (const void *)(uintptr_t)(mgr + base), 4);
    memcpy(&t.values, (const void *)(uintptr_t)(mgr + base + 8), 8);
    memcpy(&t.keys, (const void *)(uintptr_t)(mgr + base + 0x10), 8);
    memcpy(&t.capacity, (const void *)(uintptr_t)(mgr + base + 0x1C), 4);
    if (!t.count || t.count > (1u << 22) || t.capacity > (1u << 23) || !t.values || !t.keys ||
        !mem_guest_readable(t.values, (uint64_t)t.count * stride) || !mem_guest_readable(t.keys, (uint64_t)t.capacity * 8))
        t.capacity = 0;
    return t;
}

// The value of a flag, or NULL when the game has none of that name.
static const uint8_t *flag_value(const FlagTable *t, uint32_t hash) {
    if (!t->capacity || !hash) return NULL;
    const uint32_t *keys = (const uint32_t *)(uintptr_t)t->keys;
    uint32_t i = hash % t->capacity;
    for (uint32_t n = 0; n < t->capacity && keys[i * 2]; n++) {
        if (keys[i * 2] == hash)
            return keys[i * 2 + 1] < t->count
                ? (const uint8_t *)(uintptr_t)(t->values + (uint64_t)keys[i * 2 + 1] * t->stride + t->at) : NULL;
        if (++i == t->capacity) i = 0;
    }
    return NULL;
}

// Whether the save has found a place. *known: 0 when the game has no flag of that name.
static int place_done(const HintItem *it, uint64_t ktable, uint64_t kcount, const FlagTable *bools, const FlagTable *enums, int *known) {
    *known = 1;
    if (it->rule == 'G') return ktable ? key_used(ktable, kcount, it->hash) : 0;
    const uint8_t *v = flag_value(it->rule == 'B' ? bools : enums, (uint32_t)it->hash);
    if (!v) return *known = 0;
    if (it->rule == 'B') return *v != 0;
    uint32_t e;
    memcpy(&e, v, 4);
    return e == (it->rule == 'C' ? ENUM_CLEAR : ENUM_OPEN);
}

static void refresh_states(void) {
    uint64_t mgr = get_gmd_mgr(game());
    if (!mgr) return;
    uint64_t kcount = 0, ktable = key_table(mgr, &kcount);
    FlagTable bools = flag_table(mgr, GMD_BOOLS, BOOL_STRIDE, BOOL_VALUE);
    FlagTable enums = flag_table(mgr, GMD_ENUMS, ENUM_STRIDE, ENUM_VALUE);

    int found = 0, missing = 0;
    plat_mutex_lock(&lock);
    for (int r = 0; r < nregions; r++) {
        const uint8_t *v = flag_value(&bools, regions[r].tower_hash);
        regions[r].unlocked = regions[r].tower_hash ? v && *v : 1;
        missing += regions[r].tower_hash && !v;
    }
    for (int i = 0; i < nitems; i++) {
        int known, done = place_done(&items[i], ktable, kcount, &bools, &enums, &known);
        missing += !known;
        done_flags[i] = (uint8_t)done;
        found += done;
    }
    int open = 0, total = nitems;
    for (int k = 0; k < nregions; k++) open += regions[k].unlocked;
    unmarked = 0;
    plat_mutex_unlock(&lock);
    static int logged = -1;
    if (found != logged)
        rt_log("map hints: %d of %d places found, %d regions open, %d flags unknown to the game", found, total, open, missing), logged = found;
}

int map_hints_nearest(unsigned kinds, const float from[3], float range, float out[3], uint32_t *id) {
    uint64_t mgr = get_gmd_mgr(game());
    if (!mgr) return -1;
    uint64_t kcount = 0, ktable = key_table(mgr, &kcount);
    FlagTable bools = flag_table(mgr, GMD_BOOLS, BOOL_STRIDE, BOOL_VALUE);
    FlagTable enums = flag_table(mgr, GMD_ENUMS, ENUM_STRIDE, ENUM_VALUE);
    float best = range * range;
    plat_mutex_lock(&lock);
    int found = nitems ? 0 : -1;
    for (int i = 0; i < nitems; i++) {
        const HintItem *it = &items[i];
        if (!(kinds >> it->kind & 1)) continue;
        const float dx = it->x - from[0], dy = it->y - from[1], dz = it->z - from[2], d = dx * dx + dy * dy + dz * dz;
        int known;
        if (!(d < best) || place_done(it, ktable, kcount, &bools, &enums, &known) || !known) continue;
        if (it->kind == MH_KIND_SHRINE) {   // one the player has found is a place to travel to, cleared or not
            uint32_t state;
            memcpy(&state, flag_value(&enums, (uint32_t)it->hash), 4);
            if (state == ENUM_OPEN || state == ENUM_ENTER) continue;
        }
        best = d, found = 1;
        out[0] = it->x, out[1] = it->y, out[2] = it->z;
        *id = (uint32_t)(it->hash ^ it->hash >> 32);
    }
    plat_mutex_unlock(&lock);
    return found;
}

// Whether one of the map's own lists or views has the D-pad. Its lists (stamps, the sensor's targets, travel) take the
// focus, which the plain map never has; Hero's Path does not, but has its points.
static int map_busy(uint64_t scr) {
    const struct Game *g = game();
    uint64_t points = 0;
    if (!g || !mem_guest_readable(scr + g->path_points, 8)) return 1;
    memcpy(&points, (const void *)(uintptr_t)(scr + g->path_points), 8);
    char name[48];
    uint64_t node = 0;
    return points || (menu_ui_focus(name, sizeof name, &node) && node);
}

void map_hints_guest(Cpu *c) {
    (void)c;
    static uint64_t last_poll_ms, last_mark_ms;
    static int was_open;
    if (sensor_targets_on()) map_hints_available();   // keeps the list fresh for it
    if (parse_mode() == MH_MODE_OFF) {
        map_screen = 0;
        was_open = 0;
        return;
    }
    uint64_t now = plat_now_ms();
    if (now - last_poll_ms < 50) return;
    last_poll_ms = now;

    uint64_t scr = map_view_screen();

    blocked = scr && map_busy(scr);
    if (scr && !was_open) {
        load_catalog();
        last_mark_ms = 0;
    }
    was_open = scr != 0;
    if (scr && nitems > 0 && (unmarked || now - last_mark_ms > 1000)) {
        refresh_states();
        last_mark_ms = now;
    }
    map_screen = scr;
}

// D-pad Down changes the map's layer in the game. While hints are on, the game gets it only when the button is let go
// within HOLD_MS, as a press of TAP_MS; held longer it shows the hints and the layer stays.
#define HOLD_MS 220
#define TAP_MS 70

uint64_t map_hints_buttons(uint64_t buttons, uint64_t now) {
    static uint64_t down_ms, tap_until;
    static int ours;   // this press began on the open map
    const uint64_t bit = 1ull << B_DOWN;
    int down = (buttons & bit) != 0, on = parse_mode() != MH_MODE_OFF && map_screen && !blocked;
    if (down && !down_ms) down_ms = now ? now : 1, ours = on;
    if (!on) ours = 0;
    held = down && ours && now - down_ms >= HOLD_MS;
    if (!down) {
        if (down_ms && ours && now - down_ms < HOLD_MS) tap_until = now + TAP_MS;
        down_ms = 0, ours = 0;
    }
    if (ours) buttons &= ~bit;
    if (now < tap_until) buttons |= bit;
    return buttons;
}

int map_hints_available(void) {
    static uint64_t looked_ms;
    uint64_t now = plat_now_ms();
    if (!looked_ms || now - looked_ms > 3000) load_catalog(), looked_ms = now;   // the menu asks each frame
    plat_mutex_lock(&lock);
    int n = nitems;
    plat_mutex_unlock(&lock);
    return n > 0;
}

int map_hints_live(void) {
    if (parse_mode() == MH_MODE_OFF) return 0;
    return map_screen != 0 && (fade_alpha > 0.005f || held);
}

static int kind_enabled(int k) {
    switch (k) {
    case MH_KIND_KOROK:  return cfg_bool("TOTK_MAP_HINTS_KOROKS");
    case MH_KIND_SHRINE: return cfg_bool("TOTK_MAP_HINTS_SHRINES");
    case MH_KIND_CAVE:   return cfg_bool("TOTK_MAP_HINTS_CAVES");
    case MH_KIND_BOSS:   return cfg_bool("TOTK_MAP_HINTS_BOSSES");
    case MH_KIND_CHEST:  return cfg_bool("TOTK_MAP_HINTS_CHESTS");
    default: return 0;
    }
}

static float fuzzy_world_radius(int kind) {
    switch (kind) {
    case MH_KIND_KOROK:  return 110.0f;
    case MH_KIND_SHRINE: return 130.0f;
    case MH_KIND_CAVE:   return 120.0f;
    case MH_KIND_BOSS:   return 140.0f;
    case MH_KIND_CHEST:  return 95.0f;
    default: return 110.0f;
    }
}

int map_hints_snapshot(int *mode_out, float *alpha_out, MapHintDot *out, int max,
                       char *hovered_label, int hovered_cap, MapHintRegionStats *region_out) {
    if (hovered_label && hovered_cap > 0) hovered_label[0] = 0;
    if (region_out) memset(region_out, 0, sizeof *region_out);

    int mode = parse_mode();
    if (mode_out) *mode_out = mode;

    uint64_t now = plat_now_ms();
    float dt = last_fade_ms ? (float)(now - last_fade_ms) * 0.001f : 0.016f;
    if (dt > 0.1f) dt = 0.1f;
    last_fade_ms = now;

    uint64_t scr = map_screen;
    float target = mode != MH_MODE_OFF && scr && held ? 1.0f : 0.0f;
    float step = dt / 0.18f;
    if (fade_alpha < target) fade_alpha = fminf(target, fade_alpha + step);
    else if (fade_alpha > target) fade_alpha = fmaxf(target, fade_alpha - step);

    if (alpha_out) *alpha_out = fade_alpha;
    MapView v;
    if (fade_alpha <= 0.005f || !map_view_read(scr, &v) || v.floor_map) return 0;
    const float side = mirror_world_on() ? -1.f : 1.f;   // the mirrored world mirrors the map (mirror_hud.c)

    int en[MH_KIND_COUNT];
    for (int k = 0; k < MH_KIND_COUNT; k++) en[k] = kind_enabled(k);

    int n = 0;
    float best_hover = 1e9f;

    plat_mutex_lock(&lock);
    if (unmarked) {   // rather none for a moment than places already found
        plat_mutex_unlock(&lock);
        return 0;
    }

    // The region nearest to the map's cursor.
    int cur_reg = -1;
    if (nregions > 0) {
        float best_d2 = 1e30f;
        float wz = -v.cy;
        for (int r = 0; r < nregions; r++) {
            float dx = regions[r].x - v.cx, dz = regions[r].z - wz;
            float d2 = dx * dx + dz * dz;
            if (d2 < best_d2) best_d2 = d2, cur_reg = r;
        }
    }

    if (region_out && cur_reg >= 0 && regions[cur_reg].unlocked) {
        region_out->valid = 1;
        region_out->unlocked = 1;
        snprintf(region_out->name, sizeof region_out->name, "%s", regions[cur_reg].name);
        for (int k = 0; k < MH_KIND_COUNT; k++) region_out->enabled[k] = en[k];
    }

    for (int i = 0; i < nitems; i++) {
        const HintItem *it = &items[i];
        int reg_ok = (nregions == 0) || (it->region < nregions && regions[it->region].unlocked);
        if (!reg_ok) continue;

        if (region_out && region_out->valid && it->region == cur_reg && it->layer == v.layer) {
            region_out->total[it->kind]++;
            if (done_flags[i]) region_out->done[it->kind]++;
        }

        if (done_flags[i] || it->layer != v.layer || !en[it->kind]) continue;
        if (n >= max) continue;

        float wx = it->x, wz = it->z, rad_layout = 0.0f;
        if (mode == MH_MODE_FUZZY) {
            float rw = fuzzy_world_radius(it->kind);
            float ox = 0, oz = 0;
            map_hints_fuzzy_offset(it->hash, rw, &ox, &oz);
            wx += ox;
            wz += oz;
            rad_layout = 3.0f * v.zoom * rw;
            if (rad_layout < 14.0f) rad_layout = 14.0f;
            if (rad_layout > 180.0f) rad_layout = 180.0f;
        }

        float lx = side * 3.0f * v.zoom * (wx - v.cx);
        float ly = 3.0f * v.zoom * (-wz - v.cy);
        if (fabsf(lx) > 1050.0f || fabsf(ly) > 650.0f) continue;

        MapHintDot d = {0};
        d.lx = lx;
        d.ly = ly;
        d.radius = rad_layout;
        d.kind = it->kind;
        snprintf(d.label, sizeof d.label, "%s", it->label);
        out[n++] = d;

        // Check if map cursor (at layout 0, 0) hovers this hint.
        float dist = hypotf(lx, ly);
        float hit_r = (mode == MH_MODE_FUZZY) ? rad_layout : 22.0f;
        if (dist <= hit_r && dist < best_hover && hovered_label && hovered_cap > 0) {
            best_hover = dist;
            snprintf(hovered_label, (size_t)hovered_cap, "%s", it->label);
        }
    }

    if (region_out && region_out->valid) {
        int any = 0, all_done = 1;
        for (int k = 0; k < MH_KIND_COUNT; k++) {
            if (!en[k]) continue;
            if (region_out->total[k] > 0) {
                any = 1;
                if (region_out->done[k] < region_out->total[k]) all_done = 0;
            }
        }
        region_out->complete = any && all_done;
    }

    plat_mutex_unlock(&lock);
    return n;
}
