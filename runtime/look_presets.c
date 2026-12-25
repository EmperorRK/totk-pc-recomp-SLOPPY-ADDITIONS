// Look presets: the picture settings as named text files (look-presets/<name>.txt next to totk.exe), and presets that
// switch by themselves with the time of day and the part of the world Link is in.
//
// Which settings belong to a preset is the settings table's to say (cfg.c metas[], the rows marked LOOK), so a new
// picture setting joins by its flag alone. A file holds "key = value" lines as totk.ini does, only for settings away
// from their default: one that is not listed is at its default, also when it is newer than the file. The weather is the
// exception: a file without it leaves the player's own.
//
// Switching never touches the player's settings. The values in effect lie over them (cfg.c cfg_overlay_set), so
// totk.ini keeps what the player chose, the menu shows it, and switching off hands every setting back at once.
//
// The mix is a weight per preset. The clock moves the weight between the day and the night preset; a change of area, or
// any other jump, fades from the weights in effect to the new ones. A setting with a range ("0..100") takes the weighted
// mean, any other the value with the most weight behind it, so it switches once, halfway.
//
// Where Link is, first match first:
//   shrine  what the game's own query "in a small dungeon" reads (1.2.1 main+0x69A030, 1.4.3 main+0x4CB1A0): the
//           seventh component of the current scene, +0xECF8, +0x150 is set while a shrine is loaded
//   Depths  Link's height below DEPTHS_Y
//   cave    the query behind the game's "in cave" checks (1.2.1 main+0x212B098, 1.4.3 main+0x2733FC8): the actor's
//           component at +0x228, +0x518 asked how deep in a cave it is (1.2.1 main+0x9DDD98, 1.4.3 main+0x72A940), not 0
//   sky     Link's height above SKY_ENTER, until below SKY_LEAVE (the surface's peaks end under 780, the lowest
//           islands people stand on begin above)
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cfg.h"
#include "cpu.h"
#include "garments.h"
#include "host.h"
#include "layout.h"
#include "look_presets.h"
#include "platform/platform.h"

#define DIR "look-presets"
#define EXT ".txt"
#define BACKUP "before last load"
#define DEPTHS_Y (-250.f)
#define SKY_ENTER 850.f
#define SKY_LEAVE 790.f
#define SAMPLE_READS 15    // pad reads between two looks at where Link is: the actor search walks a list
#define STEP_FADE_MS 50    // the shortest time between two steps of an area's fade
#define STEP_CLOCK_MS 200  // the same while only the clock moves the mix: slow enough that finer steps do not show

enum { MAX_KEYS = 512, MAX_FILE = 1 << 16, OWN = LOOK_SLOTS, SETS };

const char *const look_slot_keys[LOOK_SLOTS] = {"TOTK_LOOK_FALLBACK", "TOTK_LOOK_DAY",  "TOTK_LOOK_NIGHT",
                                                "TOTK_LOOK_SKY",      "TOTK_LOOK_DEPTHS", "TOTK_LOOK_CAVE",
                                                "TOTK_LOOK_SHRINE"};
static const char *const slot_names[LOOK_SLOTS] = {"fallback", "day", "night", "sky", "Depths", "cave", "shrine"};

// ---- the settings a preset holds

typedef struct {
    const CfgMeta *m;
    char name[72];     // with TOTK_
    int fades;         // a range: its number fades
    double lo, hi;
    const char *old;   // the setting's former name, which vk_color_grade.c still reads while the new one is not set
} Key;
static Key keys[MAX_KEYS];
static int n_keys;

static const struct { const char *key, *old; } renamed[] = {
    {"COLOR_SDR_BRIGHTNESS", "TOTK_COLOR_BRIGHTNESS"}, {"COLOR_SDR_CONTRAST", "TOTK_COLOR_CONTRAST"},
    {"COLOR_SDR_SATURATION", "TOTK_COLOR_SATURATION"}, {"COLOR_SDR_GAMMA", "TOTK_COLOR_GAMMA"},
};

static void keys_init(void) {
    if (n_keys) return;
    const CfgMeta *m;
    for (int i = 0; (m = cfg_meta_at(i)) && n_keys < MAX_KEYS; i++) {
        if (!(m->live & CFG_LOOK)) continue;
        Key *k = &keys[n_keys++];
        k->m = m;
        snprintf(k->name, sizeof k->name, "TOTK_%s", m->key);
        // "0..400"; sscanf would take the first dot into the number
        const char *dots = m->values ? strstr(m->values, "..") : NULL;
        if (dots) k->fades = 1, k->lo = strtod(m->values, NULL), k->hi = strtod(dots + 2, NULL);
        for (size_t j = 0; j < sizeof renamed / sizeof *renamed; j++)
            if (!strcmp(m->key, renamed[j].key)) k->old = renamed[j].old;
    }
}

// The player's own value. One still kept under the former name counts as the setting's.
static int under_old_name(const Key *k) { return k->old && !cfg_stored_is_set(k->name) && cfg_stored_is_set(k->old); }
static const char *own_value(const Key *k) { return cfg_stored(under_old_name(k) ? k->old : k->name); }

static int is_weather(const Key *k) { return (k->m->live & CFG_LOOK_WEATHER) != 0; }

// The value a file gives for a setting, made safe: a preset comes from anywhere. A number is held to the setting's
// range, a choice has to be one of its choices, and free text (the name of a file in color-luts/) cannot leave its
// folder. 0 when the line is of no use.
static int clean_value(const Key *k, const char *v, char *out, size_t cap) {
    if (k->fades) {
        char *end;
        double d = strtod(v, &end);
        if (end == v || *end || !isfinite(d)) return 0;
        if (d < k->lo || d > k->hi) snprintf(out, cap, "%g", d < k->lo ? k->lo : k->hi);
        else snprintf(out, cap, "%s", v);
        return 1;
    }
    size_t n = strlen(v);
    if (!n || n >= cap) return 0;
    if (k->m->values) {
        if (strchr(v, '|')) return 0;
        for (const char *p = k->m->values; p; p = strchr(p, '|') ? strchr(p, '|') + 1 : NULL)
            if (!strncmp(p, v, n) && (p[n] == '|' || !p[n])) return snprintf(out, cap, "%s", v), 1;
        return 0;
    }
    for (const char *p = v; *p; p++)
        if ((unsigned char)*p < 32 || strchr("/\\:", *p)) return 0;
    snprintf(out, cap, "%s", v);
    return strcmp(v, "..") != 0;
}

// ---- files

int look_preset_name_ok(const char *name) {
    size_t n = strlen(name);
    if (!n || n >= LOOK_NAME - 8 || name[0] == '.' || name[0] == ' ' || name[n - 1] == '.' || name[n - 1] == ' ') return 0;
    if (!strcasecmp(name, "none")) return 0;   // the word for "no preset" in the settings
    for (const char *p = name; *p; p++)
        if ((unsigned char)*p < 32 || strchr("/\\:*?\"<>|", *p)) return 0;
    return 1;
}

static void path_of(const char *name, char *out, size_t cap) { snprintf(out, cap, DIR "/%s" EXT, name); }

typedef struct { char (*names)[LOOK_NAME]; int n, max; } Listing;
static int list_one(const char *file, void *ctx) {
    Listing *l = ctx;
    char name[256];
    size_t n = strlen(file);
    if (n <= sizeof EXT - 1 || n >= sizeof name) return 1;
    snprintf(name, sizeof name, "%.*s", (int)(n - (sizeof EXT - 1)), file);
    if (l->n < l->max && look_preset_name_ok(name)) snprintf(l->names[l->n++], LOOK_NAME, "%s", name);
    return l->n < l->max;
}
static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }

int look_preset_list(char names[][LOOK_NAME], int max) {
    Listing l = {names, 0, max};
    plat_file_list(DIR, EXT, list_one, &l);
    qsort(names, (size_t)l.n, LOOK_NAME, by_name);
    return l.n;
}

const char *look_preset_backup(void) { return BACKUP; }

int look_preset_folder(char *out, size_t cap) {
    plat_file_mkdir_p(DIR);
    snprintf(out, cap, "%s", DIR);
    return plat_dir_exists(DIR);
}

static unsigned files_gen = 1;   // a preset was written or deleted: loaded copies are out of date

int look_preset_save(const char *name) {
    keys_init();
    if (!look_preset_name_ok(name)) return 0;
    int weather = cfg_stored_bool("TOTK_LOOK_WEATHER"), n = 0;
    char *text = malloc(MAX_FILE), path[LOOK_NAME + 32];
    if (!text) return 0;
    int len = snprintf(text, MAX_FILE,
                       "# A look preset of TotK Recomp: put it in the " DIR " folder next to totk.exe and pick it on the\n"
                       "# Look presets page (F1, Graphics). A picture setting that is not listed is at its default.\n");
    for (int i = 0; i < n_keys && len < MAX_FILE - 512; i++) {
        const Key *k = &keys[i];
        const char *v = own_value(k);
        // the weather is written at its default too: without its lines a preset leaves the player's own weather
        if (is_weather(k) ? !weather : !strcmp(v, k->m->def)) continue;
        for (const char *p = k->m->key; *p; p++) text[len++] = (char)tolower((unsigned char)*p);
        len += snprintf(text + len, (size_t)(MAX_FILE - len), " = %.300s\n", v);
        n++;
    }
    plat_file_mkdir_p(DIR);
    path_of(name, path, sizeof path);
    int ok = plat_file_write_atomic(path, text, (size_t)len);
    free(text);
    files_gen++;
    rt_log("look: %s %s (%d settings away from their default)", ok ? "saved" : "could not write", path, n);
    return ok;
}

int look_preset_delete(const char *name) {
    char path[LOOK_NAME + 32];
    if (!look_preset_name_ok(name)) return 0;
    path_of(name, path, sizeof path);
    plat_file_delete(path);
    files_gen++;
    return !plat_file_exists(path);
}

// A preset as read: a value per setting, NULL where the file says nothing.
typedef struct { int ok; char *val[MAX_KEYS]; } Set;

static void set_free(Set *s) {
    for (int i = 0; i < n_keys; i++) free(s->val[i]);
    memset(s, 0, sizeof *s);
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static int set_read(Set *s, const char *name) {
    char path[LOOK_NAME + 32], clean[128];
    keys_init();
    set_free(s);
    if (!look_preset_name_ok(name)) return 0;
    path_of(name, path, sizeof path);
    int64_t size = plat_file_size(path);
    if (size < 0 || size > MAX_FILE) {
        rt_log("look: %s %s", path, size < 0 ? "is missing" : "is too large for a preset");
        return 0;
    }
    uint64_t got = 0;
    uint8_t *data = plat_file_read(path, &got);
    if (!data) return 0;
    char *text = malloc((size_t)got + 1);
    memcpy(text, data, (size_t)got);
    text[got] = 0;
    free(data);
    int used = 0, unused = 0;
    char *line = text;
    if (!strncmp(line, "\xEF\xBB\xBF", 3)) line += 3;   // Notepad's byte order mark
    for (char *next; line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        line = trim(line);
        char *eq = strchr(line, '=');
        if (!*line || *line == '#' || *line == ';' || *line == '[') continue;
        int i = n_keys;
        if (eq) {
            *eq = 0;
            char *key = trim(line);
            if (!strncasecmp(key, "TOTK_", 5)) key += 5;
            for (i = 0; i < n_keys && strcasecmp(keys[i].m->key, key) && (!keys[i].old || strcasecmp(keys[i].old + 5, key)); i++) {}
        }
        if (i < n_keys && clean_value(&keys[i], trim(eq + 1), clean, sizeof clean)) {
            free(s->val[i]);
            s->val[i] = strdup(clean);
            used++;
        } else {
            unused++;
        }
    }
    free(text);
    rt_log("look: read %s, %d settings%s", path, used, unused ? " (some lines are not picture settings of this version)" : "");
    return s->ok = 1;
}

int look_preset_load(const char *name) {
    static Set s;
    if (!set_read(&s, name)) return 0;
    if (strcasecmp(name, BACKUP)) look_preset_save(BACKUP);   // a click by mistake is not the end of an hour's tuning
    int weather = cfg_stored_bool("TOTK_LOOK_WEATHER"), n = 0;
    for (int i = 0; i < n_keys; i++) {
        const Key *k = &keys[i];
        const char *v = s.val[i];
        if (is_weather(k) && (!weather || !v)) continue;
        if (!v) v = k->m->def;
        if (k->old && cfg_stored_is_set(k->old)) cfg_reset(&k->old, 1), n++;   // it would show through a default
        if (cfg_from_env(k->name) || !strcmp(cfg_stored(k->name), v)) continue;
        const char *key = k->name;
        if (!strcmp(v, k->m->def)) cfg_reset(&key, 1);
        if (strcmp(cfg_stored(k->name), v)) cfg_set(k->name, v);   // a device profile can have a default of its own
        n++;
    }
    cfg_set("TOTK_COLOR_PRESET", "custom");
    cfg_save();
    rt_log("look: loaded %s, %d settings changed", name, n);
    return 1;
}

// ---- where Link is and what time it is (the guest side)

static int auto_on;                       // look_auto_tick's: 1 while switching is on
static int seen_area = LOOK_AREA_NONE;    // the last look, atomics
static int seen_seconds = -1;

static int readable(uint64_t p, size_t n) { return p >= 0x1000000 && p < 0x8000000000ull && !(p & 3) && mem_guest_readable(p, n); }
static uint64_t ptr_at(uint64_t p) { return readable(p, 8) ? LD64(p) : 0; }

static const struct Game { uint64_t module, world, cave_depth; } g121 = {0x4728538, 0x46CDF78, 0x9DDD98},
                                                                 g143 = {0x3ADD238, 0x3A83968, 0x72A940};
static const struct Game *game(void) {
    return rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : NULL;
}

static int in_shrine(const struct Game *g) {
    uint64_t scene = ptr_at(ptr_at(MOD_MAIN_BASE + g->module) + 0x1E8);
    if (!scene || !readable(scene + 0x50, 4) || (int32_t)LD32(scene + 0x50) < 7) return 0;
    uint64_t part = ptr_at(ptr_at(scene + 0x58) + 6 * 8), dungeon = part ? ptr_at(part + 0xECF8) : 0;
    return dungeon && ptr_at(dungeon + 0x150);
}

static int in_cave(Cpu *c, const struct Game *g, uint64_t actor) {
    uint64_t comps = ptr_at(actor + 0x228), part = comps ? ptr_at(comps + 0x518) : 0;
    if (!part || !readable(part, 0x148) || !readable(ptr_at(part + 0x18) + 0x228, 8)) return 0;
    Cpu keep = *c;
    rt_call(c, MOD_MAIN_BASE + g->cave_depth, 1, part);
    uint32_t bits = (uint32_t)c->v[0];
    *c = keep;
    float depth;
    memcpy(&depth, &bits, 4);
    return depth != 0.f;
}

static int world_seconds(const struct Game *g) {
    uint64_t clock = ptr_at(ptr_at(MOD_MAIN_BASE + g->world) + 0x98);
    if (!clock || !readable(clock + 0x28, 4)) return -1;
    uint32_t bits = LD32(clock + 0x28);
    float s;
    memcpy(&s, &bits, 4);
    return s >= 0 && s < 86400.f ? (int)s : -1;
}

void look_auto_guest(Cpu *c) {
    static PlatMutex lock = PLAT_MUTEX_INIT;   // several threads read the pad
    static unsigned reads;
    static int sky, last = LOOK_AREA_NONE;
    const struct Game *g = game();
    if (!g || !__atomic_load_n(&auto_on, __ATOMIC_RELAXED) || !plat_mutex_trylock(&lock)) return;
    if (reads++ % SAMPLE_READS == 0) {
        uint64_t actor = frame_player_actor();
        float p[3];
        // no Link: the title screen or a load. The last answer stays until he stands somewhere again
        if (actor && frame_step_player_pos(p) && (p[0] || p[1] || p[2])) {
            sky = p[1] > (sky ? SKY_LEAVE : SKY_ENTER);
            int area = in_shrine(g)         ? LOOK_SHRINE
                       : p[1] < DEPTHS_Y    ? LOOK_DEPTHS
                       : in_cave(c, g, actor) ? LOOK_CAVE
                       : sky                ? LOOK_SKY
                                            : LOOK_DAY;
            // two looks have to agree, so a cave's mouth does not switch back and forth
            if (area == last && area != __atomic_load_n(&seen_area, __ATOMIC_RELAXED)) {
                rt_log("look: Link is in area \"%s\" (%.0f, %.0f, %.0f)", area == LOOK_DAY ? "surface" : slot_names[area],
                       p[0], p[1], p[2]);
                __atomic_store_n(&seen_area, area, __ATOMIC_RELAXED);
            }
            last = area;
            __atomic_store_n(&seen_seconds, world_seconds(g), __ATOMIC_RELAXED);
        }
    }
    plat_mutex_unlock(&lock);
}

int look_auto_area(void) { return __atomic_load_n(&seen_area, __ATOMIC_RELAXED); }
int look_auto_minutes(void) {
    int s = __atomic_load_n(&seen_seconds, __ATOMIC_RELAXED);
    return s < 0 ? -1 : s / 60;
}

// ---- the mix (present thread)

static struct {
    unsigned version, gen;       // cfg_set_version and files_gen the fields below were read at
    int on, weather;
    char name[LOOK_SLOTS][LOOK_NAME];
    Set set[LOOK_SLOTS];
    float day_at, night_at, fade;   // minutes
    float area_fade;             // seconds
    int preview;
    int area;                    // the area and preview the current target is for
    int shown;
    float target[SETS], from[SETS], now[SETS];   // weights
    float applied[SETS];
    uint64_t fade_ns, step_ns, log_ns;
    int fading, dirty, debug;
} A = {.area = -2};

int look_preview(void) { return A.preview; }
void look_preview_set(int what) { A.preview = what >= 0 && what < 2 + LOOK_SLOTS ? what : 0; }
int look_slot_missing(int slot) { return A.on && strcmp(A.name[slot], "none") && !A.set[slot].ok; }

static float clock_minutes(const char *name) {
    int h = 0, m = 0;
    const char *v = cfg_stored(name);
    if (sscanf(v, "%d:%d", &h, &m) < 1 || h < 0 || h > 23 || m < 0 || m > 59) sscanf(cfg_meta(name)->def, "%d:%d", &h, &m);
    return (float)(h * 60 + m);
}

static void read_settings(void) {
    unsigned v = cfg_set_version();
    if (A.version == v + 1 && A.gen == files_gen) return;
    int files = A.gen != files_gen;
    A.version = v + 1, A.gen = files_gen, A.dirty = 1;
    keys_init();
    A.on = cfg_stored_bool("TOTK_LOOK_AUTO") && game();
    __atomic_store_n(&auto_on, A.on, __ATOMIC_RELAXED);
    if (!A.on) return;
    const char *dbg = cfg_get("TOTK_LOOK_DEBUG");
    A.debug = dbg && !strcmp(dbg, "1");
    A.weather = cfg_stored_bool("TOTK_LOOK_WEATHER");
    A.day_at = clock_minutes("TOTK_LOOK_DAY_START"), A.night_at = clock_minutes("TOTK_LOOK_NIGHT_START");
    A.fade = (float)cfg_stored_double("TOTK_LOOK_FADE");
    A.area_fade = (float)cfg_stored_double("TOTK_LOOK_AREA_FADE");
    for (int i = 0; i < LOOK_SLOTS; i++) {
        const char *name = cfg_stored(look_slot_keys[i]);
        if (!files && !strcmp(A.name[i], name)) continue;
        snprintf(A.name[i], sizeof A.name[i], "%s", name);
        if (strcmp(A.name[i], "none")) set_read(&A.set[i], A.name[i]);
        else set_free(&A.set[i]);
        A.area = -2;   // fade to the new preset
    }
}

static int resolve(int slot) { return A.set[slot].ok ? slot : A.set[LOOK_FALLBACK].ok ? LOOK_FALLBACK : OWN; }

// How much of the day preset the clock asks for: from a start time on, the new preset comes in over A.fade minutes.
static float day_share(float minute) {
    float day = fmodf(minute - A.day_at + 1440.f, 1440.f), night = fmodf(minute - A.night_at + 1440.f, 1440.f);
    float len = fmodf(A.night_at - A.day_at + 1440.f, 1440.f);
    if (len == 0) return 1.f;
    float fade = fminf(A.fade, fminf(len, 1440.f - len));
    float in = fade > 0 ? fminf((day < night ? day : night) / fade, 1.f) : 1.f;
    return day < night ? in : 1.f - in;
}

static void find_target(float *w) {
    int area = look_auto_area(), sec = __atomic_load_n(&seen_seconds, __ATOMIC_RELAXED);
    memset(w, 0, SETS * sizeof *w);
    if (A.preview == 1) w[OWN] = 1;
    else if (A.preview >= 2) w[resolve(A.preview - 2)] = 1;
    else if (area == LOOK_AREA_NONE) w[OWN] = 1;   // the title screen
    else if (area != LOOK_DAY) w[resolve(area)] = 1;
    else if (sec < 0) w[resolve(LOOK_FALLBACK)] = 1;
    else {
        float d = day_share((float)sec / 60.f);
        w[resolve(LOOK_DAY)] += d;
        w[resolve(LOOK_NIGHT)] += 1.f - d;
    }
}

static const char *value_in(int set, int k) {
    const Key *key = &keys[k];
    if (set == OWN || (is_weather(key) && (!A.weather || !A.set[set].val[k]))) return own_value(key);
    return A.set[set].val[k] ? A.set[set].val[k] : key->m->def;
}

// One setting's value in the mix, "" when it is the player's own.
static int apply_key(int k) {
    const Key *key = &keys[k];
    const char *v[SETS];
    float w[SETS];
    int n = 0;
    for (int s = 0; s < SETS; s++)
        if (A.now[s] > 0.0005f) v[n] = value_in(s, k), w[n++] = A.now[s];
    int same = 1, top = 0;
    for (int i = 1; i < n; i++) same &= !strcmp(v[i], v[0]);
    char text[24];
    const char *out = v[0];
    if (!same && key->fades) {
        for (int i = 1; i < n; i++)
            if (w[i] > w[top]) top = i;
        double base = strtod(v[top], NULL), sum = 0, all = 0, span = key->hi - key->lo;
        int circle = key->lo == 0 && key->hi == 360;   // a hue: the short way round
        for (int i = 0; i < n; i++) {
            double d = strtod(v[i], NULL) - base;
            if (circle) d -= 360 * round(d / 360);
            sum += w[i] * d, all += w[i];
        }
        double x = base + sum / all, q = span / 1000;
        if (circle) x = fmod(x + 360, 360);
        x = round(x / q) * q;
        snprintf(text, sizeof text, "%.4g", x);
        out = text;
    } else if (!same) {
        float best = -1;
        for (int i = 0; i < n; i++) {
            float all = 0;
            for (int j = 0; j < n; j++)
                if (!strcmp(v[i], v[j])) all += w[j];
            if (all > best + 0.0005f) best = all, out = v[i];
        }
    }
    int own = !strcmp(out, cfg_stored(key->name)) && !under_old_name(key);
    return cfg_overlay_set(key->m, own ? NULL : out, out == text);
}

static void hand_back(void) {
    int n = 0;
    for (int k = 0; k < n_keys; k++) n += cfg_overlay_set(keys[k].m, NULL, 0);
    if (n) cfg_overlay_commit();
    if (A.shown) rt_log("look: switching off, %d settings handed back", n);
    A.shown = 0, A.area = -2, A.fading = 0;
    memset(A.now, 0, sizeof A.now), memset(A.applied, 0, sizeof A.applied);
}

void look_auto_mix(char *out, size_t cap, const char *own) {
    size_t n = 0;
    if (cap) out[0] = 0;
    for (int s = 0; s < SETS && n < cap; s++) {
        int pct = (int)lroundf(A.now[s] * 100);
        if (pct > 0)
            n += (size_t)snprintf(out + n, cap - n, "%s%s %d %%", n ? ", " : "", s == OWN ? own : A.name[s], pct);
    }
}

void look_auto_tick(void) {
    read_settings();
    if (!A.on) {
        if (A.shown) hand_back();
        return;
    }
    uint64_t t = plat_now_ns();
    uint64_t gap = (A.fading ? STEP_FADE_MS : STEP_CLOCK_MS) * 1000000ull;
    int area = A.preview ? 100 + A.preview : look_auto_area();
    if (area == A.area && !A.dirty && t - A.step_ns < gap) return;
    A.step_ns = t;

    float target[SETS], jump = 0;
    find_target(target);
    for (int s = 0; s < SETS; s++) jump = fmaxf(jump, fabsf(target[s] - A.target[s]));
    // The clock moves the mix in small steps. A larger one is a new area, a new preset or a night slept away
    if (area != A.area || jump > 0.34f) {
        memcpy(A.from, A.now, sizeof A.from);
        A.fading = A.shown && A.area_fade > 0;
        A.fade_ns = t;
        A.area = area;
    }
    memcpy(A.target, target, sizeof A.target);
    float k = 1;
    if (A.fading) {
        k = (float)((double)(t - A.fade_ns) / 1e9 / A.area_fade);
        if (k >= 1) k = 1, A.fading = 0;
        k = k * k * (3 - 2 * k);
    }
    float moved = 0;
    for (int s = 0; s < SETS; s++) {
        A.now[s] = k >= 1 ? target[s] : A.from[s] + (target[s] - A.from[s]) * k;
        moved = fmaxf(moved, fabsf(A.now[s] - A.applied[s]));
    }
    int changed = 0;
    if (moved > 0.0005f || A.dirty || !A.shown) {
        for (int i = 0; i < n_keys; i++) changed += apply_key(i);
        if (changed) cfg_overlay_commit();
        memcpy(A.applied, A.now, sizeof A.applied);
    }
    A.dirty = 0, A.shown = 1;
    if (A.debug && (t - A.log_ns > 1000000000ull || (changed && !A.fading))) {
        char mix[256];
        int over = 0;
        look_auto_mix(mix, sizeof mix, "own settings");
        for (int i = 0; i < n_keys; i++) over += cfg_overlaid(keys[i].name);
        rt_log("look: %02d:%02d mix %s; %d settings overlaid, fog %s (own %s), took %.2f ms", look_auto_minutes() / 60,
               look_auto_minutes() % 60, mix, over, cfg_value("TOTK_FOG"), cfg_stored("TOTK_FOG"),
               (double)(plat_now_ns() - t) / 1e6);
        A.log_ns = t;
    }
}
